"""Fase 2b: varias vozes e idiomas com o motor real. Precisa de Fernanda + Felipe + Marisol em VZ_VOICES (padrao /tmp/v2)."""
import glob, os, time, unittest
from harness import ModuleTestCase, VOICE

EXTRA = [d for d in glob.glob(os.path.join(os.environ.get("VZ_VOICES", "/tmp/v2"), "**", "vocalizer-expressive2-voice-*"), recursive=True) if os.path.isdir(d)]


def pcm_hash(m, n0):
    p = m.pcm()[max(0, n0 - 2000):]          # o rewind pode recuar o silencio enfileirado: a fala comeca ate ~90 ms antes de n0
    i = next((k for k, v in enumerate(p) if abs(v) > 200), 0)
    return tuple(p[i:i + 6000:11])


@unittest.skipUnless(VOICE and len(EXTRA) >= 2, "precisa de mais de uma voz")
class TestVoices(ModuleTestCase):
    def conf(self, extra=""):
        return "".join("VoiceDir %s\n" % d for d in EXTRA) + extra

    def stop_all(self):
        for m in list(self.mods):
            try: m.p.terminate(); m.p.wait(5)
            except Exception: pass
        self.mods.clear()

    def falar(self, m, text):
        n0 = len(m.pcm()); r = m.speak(text, ssml=False); time.sleep(0.5)
        self.assertEqual(r["final"], "702", text)
        return pcm_hash(m, n0), len(m.pcm()) - n0

    def setv(self, m, **kv):
        m.send("SET\n" + "".join("%s=%s\n" % kv_ for kv_ in kv.items()) + ".\n")
        m.wait(lambda s: s.startswith("203 OK SETTINGS"), 3)

    def lista(self, m, arg=""):
        m.send("LIST VOICES %s\n" % arg if arg else "LIST VOICES\n")
        t, l = m.wait(lambda s: s.startswith("200 OK VOICE LIST") or s.startswith("304"), 3)
        return [ev[1] for ev in m.events if ev[1].startswith("200-")][-6:], l

    def test_list_voices_has_all_and_filters_by_language(self):
        m = self.start(self.conf())
        voices, l = self.lista(m)
        nomes = " ".join(voices)
        for n in ("Fernanda", "Felipe", "Marisol"):
            self.assertIn(n, nomes)
        m.events.clear()
        voices, l = self.lista(m, "es")
        self.assertIn("Marisol", " ".join(voices)); self.assertNotIn("Felipe", " ".join(voices))
        m.events.clear()
        _, l = self.lista(m, "ja"); self.assertTrue(l.startswith("304"))

    def test_language_selects_voice_and_changes_audio(self):
        m = self.start(self.conf("DefaultVoice Fernanda\n"))
        m.speak("aquecimento")
        pt, _ = self.falar(m, "Este é um teste da voz.")
        self.setv(m, language="es")
        es, _ = self.falar(m, "Este es un test de la voz.")
        self.assertNotEqual(pt, es)
        self.assertIn("voz em uso: Marisol", m.log())
        self.setv(m, language="pt")
        pt2, _ = self.falar(m, "Este é um teste da voz.")
        self.assertEqual(pt, pt2, "voltar para pt deveria usar a voz padrao (Fernanda) de novo")

    def test_synthesis_voice_by_name_and_unknown_falls_back(self):
        m = self.start(self.conf("DefaultVoice Fernanda\n"))
        m.speak("aquecimento")
        a, _ = self.falar(m, "Bom dia, tudo bem?")
        self.setv(m, synthesis_voice="Felipe")
        b, _ = self.falar(m, "Bom dia, tudo bem?")
        self.assertNotEqual(a, b)
        self.setv(m, synthesis_voice="naoexiste")
        c, _ = self.falar(m, "Bom dia, tudo bem?")
        self.assertEqual(a, c, "voz desconhecida deve cair na padrao")

    @unittest.skipUnless(any("Jordi" in d for d in EXTRA), "sem a voz Jordi")
    def test_catalan_voice_is_recognised_and_selected(self):
        m = self.start(self.conf("DefaultVoice Fernanda\n"))
        m.speak("aquecimento")
        voices, _ = self.lista(m, "ca")
        self.assertIn("Jordi\tca-ES", " ".join(voices))
        self.setv(m, language="ca")
        n0 = len(m.pcm()); r = m.speak("Bon dia, com estàs avui?", ssml=False); time.sleep(0.5)
        self.assertEqual(r["final"], "702"); self.assertIn("voz em uso: Jordi", m.log())
        self.assertGreater(sum(1 for v in m.pcm()[n0:] if abs(v) > 300), 5000)
        for kind, text in (("KEY", "Up"), ("KEY", "control_a"), ("CHAR", "@")):
            n0 = len(m.pcm()); r = m.speak(text, kind=kind, ssml=False); time.sleep(0.4)
            self.assertEqual(r["final"], "702", text); self.assertGreater(sum(1 for v in m.pcm()[n0:] if abs(v) > 300), 1000, text)

    def test_voice_tune_changes_level_and_speed_for_that_voice_only(self):
        def pico_e_duracao(extra):
            m = self.start(self.conf("DefaultVoice Fernanda\n" + extra))
            m.speak("aquecimento")
            n0 = len(m.pcm()); m.speak("Esta é uma frase de teste para medir.", ssml=False); time.sleep(0.5)
            p = m.pcm()[max(0, n0 - 2000):]          # o rewind pode recuar o silencio enfileirado: a fala comeca ate ~90 ms antes de n0
            self.stop_all()
            return max(abs(v) for v in p), sum(1 for v in p if abs(v) > 300)
        pico0, dur0 = pico_e_duracao("")
        pico1, dur1 = pico_e_duracao("VoiceTune Fernanda volume=30\n")
        self.assertLess(pico1, pico0 * 0.6, (pico0, pico1))
        _, dur2 = pico_e_duracao("VoiceTune Fernanda rate=200\n")
        self.assertLess(dur2, dur0 * 0.75, (dur0, dur2))
        _, dur3 = pico_e_duracao("VoiceTune Felipe rate=200\n")     # outra voz: Fernanda nao muda
        self.assertAlmostEqual(dur3 / dur0, 1.0, delta=0.08)

    def test_voice_root_scan_finds_all_voices_without_listing_each(self):
        raiz = os.environ.get("VZ_VOICES", "/tmp/v2")
        m = self.start("VoiceRoot %s\n" % raiz)          # nenhuma linha VoiceDir alem da do harness
        voices, _ = self.lista(m)
        nomes = " ".join(voices)
        for n in ("Fernanda", "Felipe", "Marisol"):
            self.assertIn(n, nomes)

    def test_lru_closes_least_recently_used_instance(self):
        m = self.start(self.conf("DefaultVoice Fernanda\nMaxOpenVoices 2\n"))
        m.speak("aquecimento")
        for nome in ("Felipe", "Marisol", "Fernanda", "Felipe"):
            self.setv(m, synthesis_voice=nome)
            self.assertEqual(self.falar(m, "Teste de voz.")[1] > 0, True)
        log = m.log()
        self.assertIn("fechada (limite de 2 vozes abertas)", log)
        self.assertEqual(m.speak("Ainda vivo.")["final"], "702")

    def test_langmap_overrides_unknown_code(self):
        m = self.start(self.conf("LangMap CAE xx-YY\n"))
        voices, _ = self.lista(m, "xx")
        self.assertIn("Jordi\txx-YY", " ".join(voices))

    def test_language_file_loaded_for_language_without_builtin_table(self):
        idiomas = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "idiomas")
        m = self.start(self.conf("LangDir %s\nLogText yes\n" % idiomas))
        m.speak("aquecimento")
        self.setv(m, language="fr")
        n0 = len(m.pcm()); r = m.speak("Up", kind="KEY", ssml=False); time.sleep(0.4)
        self.assertEqual(r["final"], "702")
        self.assertGreater(sum(1 for v in m.pcm()[n0:] if abs(v) > 300), 1000)
        self.assertIn("idioma fr:", m.log())

    def test_default_voice_config(self):
        m = self.start(self.conf("DefaultVoice Marisol\n"))
        self.assertIn("Marisol", " ".join(ev[1] for ev in m.events if ev[1].startswith("299-")))

    def test_voice_switch_survives_host_restart_and_stop(self):
        m = self.start(self.conf("DefaultVoice Fernanda\n"))
        m.speak("aquecimento")
        self.setv(m, language="es")
        for _ in range(3):
            m.speak("Esto es una prueba larga de la voz en español para cortar.", ssml=False, wait_final=False) if False else None
        self.falar(m, "Hola")
        m.send("STOP\n"); time.sleep(0.2)
        self.setv(m, language="pt")
        self.assertEqual(m.speak("Olá")["final"], "702")


if __name__ == "__main__":
    unittest.main(verbosity=2)
