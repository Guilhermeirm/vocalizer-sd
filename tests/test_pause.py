"""v6: PAUSE do protocolo (como no RHVoice e no ibmtts): para na proxima marca de indice e avisa 704 PAUSE."""
import time
from harness import ModuleTestCase

TEXTO = ('<mark name="0:5"/>Primeira parte da frase que fala um pouco, <mark name="45:50"/>segunda parte que tambem fala um pouco, '
         '<mark name="95:100"/>terceira parte para ocupar mais tempo de audio, <mark name="150:155"/>quarta e ultima parte da frase.')


class TestPause(ModuleTestCase):
    def test_pause_stops_at_next_mark_and_reports_704(self):
        m = self.start("")
        m.speak("aquecimento"); time.sleep(0.3)
        since = m.mark(); m.send("SPEAK\n<speak>%s</speak>\n.\n" % TEXTO)
        m.wait(lambda s: s.startswith("701"), 5, since)
        time.sleep(0.15); m.send("PAUSE\n")
        t, ev = m.wait(lambda s: s[:3] in ("704", "702", "703"), 10, since)
        self.assertIsNotNone(ev); self.assertTrue(ev.startswith("704"), ev)
        time.sleep(0.4)
        with m.lock: evs = [l for _, l in m.events[since:]]
        self.assertTrue(any(e.startswith("700") for e in evs), evs)          # pelo menos uma marca antes de pausar
        self.assertFalse(any(e.startswith("702") for e in evs), evs)         # e a fala nao terminou
        self.assertIn("PAUSE: fala parada na marca", m.log())

    def test_pause_without_marks_lets_speech_end(self):
        m = self.start("")
        since = m.mark(); m.send("SPEAK\n<speak>Uma frase sem marcas nenhuma.</speak>\n.\n")
        m.wait(lambda s: s.startswith("701"), 5, since); m.send("PAUSE\n")
        t, ev = m.wait(lambda s: s[:3] in ("704", "702", "703"), 10, since)
        self.assertTrue(ev.startswith("702"), ev)

    def test_next_speak_works_after_pause(self):
        m = self.start("")
        since = m.mark(); m.send("SPEAK\n<speak>%s</speak>\n.\n" % TEXTO)
        m.wait(lambda s: s.startswith("701"), 5, since); time.sleep(0.15); m.send("PAUSE\n")
        m.wait(lambda s: s[:3] in ("704", "702"), 10, since)
        r = m.speak("Depois da pausa."); self.assertEqual(r["final"], "702")
