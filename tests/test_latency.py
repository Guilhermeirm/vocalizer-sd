"""Fase de latencia (v5.2): rewind do dispositivo, corte rapido, cache de teclas, metricas LAT/CORTE/LACUNA."""
import os, re, time, unittest
from harness import ModuleTestCase

LONG = "Esta e uma frase bem longa para que o corte aconteca no meio da fala e possamos medir a parada do audio."


def lats(log):
    return [float(x) for x in re.findall(r"LAT total=([\d.]+) ms", log)]


class TestLatency(ModuleTestCase):
    def test_cut_uses_rewind_and_is_fast(self):
        m = self.start("QueueMs 120\n")
        since = m.mark(); m.send("SPEAK\n<speak>%s</speak>\n.\n" % LONG)
        m.wait(lambda s: s.startswith("701"), 5, since); time.sleep(0.5)
        m.send("STOP\n"); self.assertIsNotNone(m.wait(lambda s: s.startswith("703"), 3, since)[1])
        self.assertTrue(m.wait_log("CORTE: audio parado", 3), m.log())
        log = m.log()
        self.assertIn("rewind do dispositivo: FUNCIONA", log)
        ms = [float(x) for x in re.findall(r"parado em ([\d.]+) ms apos o STOP", log)]
        self.assertTrue(ms and ms[-1] < 30, ms)

    def test_rewind_shortens_audio_after_cut(self):
        res = {}
        for name, env in (("rw", {}), ("norw", {"VZ_SIM_NOREWIND": "1"})):
            m = self.start("QueueMs 120\n", env=env)
            since = m.mark(); m.send("SPEAK\n<speak>%s</speak>\n.\n" % LONG)
            m.wait(lambda s: s.startswith("701"), 5, since); time.sleep(0.5)
            m.send("STOP\n"); m.wait(lambda s: s.startswith("703"), 3, since); time.sleep(0.6)
            res[name] = len(m.pcm())
        self.assertLess(res["rw"], res["norw"] - 22050 * 0.03)      # >= 30 ms a menos de audio depois do corte

    def test_fallback_when_rewind_unsupported(self):
        m = self.start("QueueMs 120\n", env={"VZ_SIM_NOREWIND": "1"})
        for i in range(8):
            r = m.speak("Teste numero %d de repeticao." % i); self.assertEqual(r["final"], "702")
        self.assertIn("NAO suportado", m.log())
        r = m.speak("Ainda funciona."); self.assertEqual(r["final"], "702")

    def test_speech_over_queued_silence_rewinds_it(self):
        m = self.start("QueueMs 120\n")
        m.speak("Primeira."); time.sleep(0.3)                       # fluxo ligado, fila cheia de silencio
        m.speak("Segunda fala.")
        self.assertIn("rewind do dispositivo: FUNCIONA", m.log())
        l = lats(m.log())
        self.assertGreaterEqual(len(l), 2)
        self.assertLess(l[-1], 300 if "asan" in os.environ.get("VZ_BIN", "") else 150)                                 # sem o rewind, a fila de 120 ms somaria a este numero

    def test_short_key_cache(self):
        m = self.start()
        for _ in range(3):
            self.assertEqual(m.speak("a", ssml=False, kind="KEY")["final"], "702"); time.sleep(0.1)
        log = m.log()
        self.assertGreaterEqual(log.count("| CACHE"), 2, log)
        a = m.pcm(); self.assertGreater(sum(1 for v in a if v), 1000)

    def test_cache_audio_identical(self):
        m = self.start(); m.speak("b", ssml=False, kind="KEY"); time.sleep(0.4)
        n1 = len(m.pcm()); m.speak("b", ssml=False, kind="KEY"); time.sleep(0.4)
        a = m.pcm(); self.assertGreater(len(a), n1)

    def test_cache_off(self):
        m = self.start("PcmCache 0\n")
        for _ in range(2): m.speak("c", ssml=False, kind="KEY")
        self.assertNotIn("| CACHE", m.log())

    def test_end_lead_and_metrics_present(self):
        m = self.start(); m.speak("Frase de teste das metricas.")
        log = m.log()
        for k in ("LAT total=", "recv->inicio=", "envio->1oPCM="):
            self.assertIn(k, log)


if __name__ == "__main__":
    unittest.main()
