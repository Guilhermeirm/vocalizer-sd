"""Estresse: muitas falas curtas identicas, cancelamentos em tempos aleatorios, fim natural no meio.
Invariante: cada fala aceita (200 OK SPEAKING) recebe EXATAMENTE um evento final (702 ou 703), BEGIN no maximo um."""
import random, time, unittest
from harness import ModuleTestCase

CURTOS = ['<speak><mark name="0:5"/>enter</speak>', '<speak><mark name="0:6"/>espaço</speak>', '<speak><mark name="0:9"/>backspace</speak>']
LONGO = "<speak>" + "Este é um texto longo para testar. " * 5 + "</speak>"


class TestStress(ModuleTestCase):
    def run_cycles(self, seed, n):
        m = self.start()
        rnd = random.Random(seed)
        live = begin = False
        problems = []
        def handle(e, ctx):
            nonlocal live, begin
            if e.startswith("200 OK SPEAKING"): live = True; begin = False
            elif e.startswith("701"):
                if not live: problems.append((ctx, "BEGIN sem fala viva"))
                elif begin: problems.append((ctx, "BEGIN duplicado"))
                begin = True
            elif e[:3] in ("702", "703"):
                if not live: problems.append((ctx, "evento final sem fala viva"))
                live = begin = False
        idx = 0
        def drain(ctx):
            nonlocal idx
            with m.lock: new = [l for t, l in m.events[idx:]]; idx += len(new)
            for e in new: handle(e, ctx)
        for i in range(n):
            txt = rnd.choice(CURTOS) if rnd.random() < 0.9 else LONGO
            m.send("SPEAK\n%s\n.\n" % txt)
            end = time.time() + 10
            while not live and time.time() < end:
                drain(i); time.sleep(0.002)
            if not live:
                problems.append((i, "sem 200 OK")); break
            mode = rnd.choice(["stop_early", "stop_early", "stop_mid", "natural"])
            if txt == LONGO and mode == "natural": mode = "stop_mid"
            d = {"stop_early": rnd.choice([0.002, 0.01, 0.03, 0.06]), "stop_mid": rnd.choice([0.08, 0.15, 0.3]), "natural": 5.0}[mode]
            t0 = time.time(); sent = False; deadline = t0 + 12
            while live and time.time() < deadline:
                if not sent and time.time() - t0 >= d: m.send("STOP\n"); sent = True
                drain(i); time.sleep(0.003)
            if live: problems.append((i, "fala sem evento final", mode)); live = False
            time.sleep(rnd.choice([0, 0.005, 0.012, 0.02, 0.04, 0.09, 0.15]))
            drain(i)
        time.sleep(0.4); drain(n)
        self.assertEqual(problems, [])
        self.assertIsNone(m.p.poll())

    def test_stress_seed_1(self): self.run_cycles(1, 60)
    def test_stress_seed_2(self): self.run_cycles(2, 60)


if __name__ == "__main__":
    unittest.main(verbosity=2)
